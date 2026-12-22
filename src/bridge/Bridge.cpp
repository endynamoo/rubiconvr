// The game bridge's start (bridge/Bridge.h): the exe's layout and build, the resolver, the log lines and
// the status file. The plain code is read as data, once, to check the signatures; nothing is written to it.
#include "bridge/Bridge.h"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include "common/Log.h"
#include "common/LogFormat.h"
#include "mod_version.h"

namespace rv::bridge {
namespace {

std::once_flag g_once;
std::atomic<bool> g_started{false};
std::atomic<uint32_t> g_features{0};
AddressTable g_table;  // written once in Start, before g_started

// No C++ objects in these two: __try needs a frame without unwinding.
bool CopyGuarded(void* dst, const void* src, size_t n) {
    __try {
        std::memcpy(dst, src, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

// The resolver reads the plain code where it is mapped (on the known build a few bytes at each
// signature's place; elsewhere a scan): a fault ends it with every address missing.
bool ResolveGuarded(const ImageLayout& image, const uint8_t* text, const BuildId& build, AddressTable* out) {
    __try {
        *out = Resolve(image, text, build, Defs(), kAddrCount);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

// Whether [a, a+n) is committed and readable all through, with no guard page (touching one would
// change it), page region by region.
bool PlainReadable(uintptr_t a, size_t n) {
    for (uintptr_t p = a; p < a + n;) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<const void*>(p), &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
            (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
            !(mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                             PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
            return false;
        p = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return true;
}

std::wstring ExePath() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return path;
}

bool ReadFileVersion(const std::wstring& path, BuildId* b, std::string* text) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!size) return false;
    std::vector<unsigned char> block(size);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT infoSize = 0;
    if (!GetFileVersionInfoW(path.c_str(), 0, size, block.data()) ||
        !VerQueryValueW(block.data(), L"\\", reinterpret_cast<void**>(&info), &infoSize) || !info ||
        infoSize < sizeof(VS_FIXEDFILEINFO))
        return false;
    b->versionMS = info->dwFileVersionMS;
    b->versionLS = info->dwFileVersionLS;
    *text = logformat::FileVersion(info->dwFileVersionMS, info->dwFileVersionLS);
    return true;
}

void WriteStatusFile(const std::wstring& exePath, const std::string& text) {
    std::wstring dir = exePath;
    const size_t slash = dir.find_last_of(L"\\/");
    dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    const std::wstring path = dir + kStatusFile;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                           nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        Log("bridge: could not write %ls (error %lu)", kStatusFile, GetLastError());
        return;
    }
    DWORD written = 0;
    WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(f);
}

void StartOnce() {
    const uint64_t t0 = GetTickCount64();
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    // The headers: the first page of the image, as mapped.
    uint8_t headers[0x1000];
    ImageLayout image;
    if (!base || !PlainReadable(base, sizeof(headers)) || !CopyGuarded(headers, reinterpret_cast<const void*>(base), sizeof(headers)) ||
        !ParseImage(headers, sizeof(headers), base, &image)) {
        Log("bridge: the game's exe headers could not be read: every game feature is OFF");
        g_started.store(true, std::memory_order_release);
        return;
    }
    SetProcessImage(image);

    BuildId build;
    build.timestamp = image.timestamp;
    build.imageSize = static_cast<uint32_t>(image.size);
    std::string version = "?";
    const std::wstring exe = ExePath();
    ReadFileVersion(exe, &build, &version);

    // The plain code, read where it is mapped (never the packer's second code section).
    const Section* text = image.PlainText();
    const uint8_t* code = nullptr;
    if (text && text->size && PlainReadable(base + text->rva, text->size))
        code = reinterpret_cast<const uint8_t*>(base + text->rva);
    if (!ResolveGuarded(image, code, build, &g_table)) {
        Log("bridge: reading the exe's code faulted: every game feature is OFF");
        g_table = AddressTable{};
        g_table.base = base;
    }

    const uint32_t mask = Available(g_table, Defs());
    g_features.store(mask, std::memory_order_release);
    g_started.store(true, std::memory_order_release);

    Log("bridge: game %s, image 0x%llX size 0x%llX, PE time 0x%08X: %s (in %llu ms)", version.c_str(),
        static_cast<unsigned long long>(base), static_cast<unsigned long long>(image.size), image.timestamp,
        g_table.knownBuild ? "the known build, 1.9.0.0" : "NOT the known build: signatures decide, writes off",
        static_cast<unsigned long long>(GetTickCount64() - t0));
    for (int i = 0; i < kAddrCount; ++i) Log("bridge: %s", AddressLine(Defs()[i], g_table.at[i]).c_str());
    for (const auto& f : kFeatureDefs) {
        if (mask & Bit(f.id))
            Log("bridge: %s on", f.name);
        else
            Log("bridge: %s OFF: %s", f.name, WhyOff(f, g_table, Defs()).c_str());
    }
    WriteStatusFile(exe, StatusText(g_table, Defs(), version.c_str(), RUBICONVR_VERSION));
}

}  // namespace

void Start() { std::call_once(g_once, StartOnce); }
bool Started() { return g_started.load(std::memory_order_acquire); }

const AddressTable& Table() {
    static const AddressTable kNone{};
    return Started() ? g_table : kNone;
}

bool Has(Feature f) { return (g_features.load(std::memory_order_acquire) & Bit(f)) != 0; }

}  // namespace rv::bridge
