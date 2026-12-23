// The recorded sounds' file (sound/Pack.h has its form and checks it): found next to rubiconvr.asi and read once.
#include <windows.h>

#include <new>
#include <string>
#include <vector>

#include "common/Log.h"
#include "sound/Pack.h"

namespace rv::sound {
namespace {

// The folder of the module this code is in: rubiconvr.asi's (a self-test: its own).
std::wstring OwnFolder() {
    HMODULE own = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&OwnFolder), &own)) {
        return {};
    }
    std::wstring path(32768, L'\0');
    const DWORD n = GetModuleFileNameW(own, path.data(), static_cast<DWORD>(path.size()));
    if (n == 0 || n >= path.size()) return {};
    path.resize(n);
    const size_t slash = path.find_last_of(L"\\/");
    path.resize(slash == std::wstring::npos ? 0 : slash + 1);
    return path;
}

std::string ReadIt(const std::wstring& path, Pack* out) {
    const HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? "it is not there" : "it cannot be opened (error " + std::to_string(error) + ")";
    }
    struct Closer {
        HANDLE h;
        ~Closer() { CloseHandle(h); }
    } closer{f};
    LARGE_INTEGER size{};
    if (GetFileType(f) != FILE_TYPE_DISK || !GetFileSizeEx(f, &size)) return "it is not a file";
    if (size.QuadPart < pak::kHeader) return "it is too short for a pack";
    if (static_cast<uint64_t>(size.QuadPart) > pak::kMostBytes) return "it is too big for a pack";
    std::vector<uint8_t> bytes(static_cast<size_t>(size.QuadPart));
    DWORD got = 0;
    if (!ReadFile(f, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr) || got != bytes.size()) {
        return "it cannot be read (error " + std::to_string(GetLastError()) + ")";
    }
    return ReadPack(bytes.data(), bytes.size(), out);
}

}  // namespace

std::string ReadPackFile(const std::wstring& path, Pack* out) {
    *out = Pack{};  // ReadPack fills it whole or not at all
    try {
        return ReadIt(path, out);
    } catch (const std::bad_alloc&) {
        return "there is no memory for it";
    } catch (...) {
        return "it cannot be read";
    }
}

const Pack& Recorded() {
    static Pack pack;
    static bool read = false;
    if (read) return pack;
    read = true;
    const std::wstring folder = OwnFolder();
    const std::string wrong = folder.empty() ? "the mod's own folder is not known" : ReadPackFile(folder + kPackFile, &pack);
    if (!wrong.empty()) {
        Log("sound: %ls next to rubiconvr.asi: %s. The recorded sounds are SILENT (an empty gun, a magazine taken, drawn in, home, a part shut, the rack, a weapon "
            "stowed and drawn); all else goes on", kPackFile, wrong.c_str());
        return pack;
    }
    std::string none;
    for (int c = 0; c < kClips; ++c) {
        if (!pack.takes[c]) none += std::string(none.empty() ? "" : ", ") + NameOf(static_cast<Clip>(c));
    }
    Log("sound: %ls: %d recorded sounds, %.1f MB%s%s", kPackFile, pack.Count(), static_cast<double>(pack.Samples() * sizeof(float)) / 1e6,
        none.empty() ? "" : "; none for: ", none.c_str());
    return pack;
}

}  // namespace rv::sound
