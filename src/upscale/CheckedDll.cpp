// A DLL from beside the mod, loaded only if it is what it says it is (upscale/CheckedDll.h). Written new for Rubicon Eyes.
#include "upscale/CheckedDll.h"

#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

#include <cstdio>
#include <cstring>

#include "launcher/Archive.h"  // SHA-256

#pragma comment(lib, "wintrust.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "version.lib")

namespace rv::upscale {
namespace {

std::string Narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

void ReadVersion(const std::wstring& path, DllInfo& info) {
    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (!size) return;
    std::vector<unsigned char> block(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, block.data())) return;
    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT len = 0;
    if (VerQueryValueW(block.data(), L"\\", reinterpret_cast<void**>(&fixed), &len) && fixed && len >= sizeof(*fixed)) {
        info.version[0] = HIWORD(fixed->dwFileVersionMS);
        info.version[1] = LOWORD(fixed->dwFileVersionMS);
        info.version[2] = HIWORD(fixed->dwFileVersionLS);
        info.version[3] = LOWORD(fixed->dwFileVersionLS);
    }
    struct Lang {
        WORD language;
        WORD codePage;
    };
    Lang* langs = nullptr;
    if (!VerQueryValueW(block.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&langs), &len) || !langs ||
        len < sizeof(Lang)) {
        return;
    }
    auto text = [&](const wchar_t* key) -> std::string {
        wchar_t query[96];
        swprintf_s(query, L"\\StringFileInfo\\%04x%04x\\%s", langs[0].language, langs[0].codePage, key);
        wchar_t* value = nullptr;
        UINT chars = 0;
        if (!VerQueryValueW(block.data(), query, reinterpret_cast<void**>(&value), &chars) || !value || !chars) return {};
        return Narrow(std::wstring(value, wcsnlen(value, chars)));
    };
    info.company = text(L"CompanyName");
    info.description = text(L"FileDescription");
}

// WinVerifyTrust on the held file (its embedded signature), no online revocation check; then the signer's name from the certificate.
void ReadSignature(const std::wstring& path, HANDLE held, DllInfo& info) {
    WINTRUST_FILE_INFO file{};
    file.cbStruct = sizeof(file);
    file.pcwszFilePath = path.c_str();
    file.hFile = held;
    WINTRUST_DATA data{};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &file;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_NONE;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    info.trust = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    info.signedByAnyone = info.trust == 0;

    HCERTSTORE store = nullptr;
    HCRYPTMSG msg = nullptr;
    DWORD encoding = 0, contentType = 0, formatType = 0;
    if (!CryptQueryObject(CERT_QUERY_OBJECT_FILE, path.c_str(), CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
                          CERT_QUERY_FORMAT_FLAG_BINARY, 0, &encoding, &contentType, &formatType, &store, &msg, nullptr)) {
        return;
    }
    DWORD signerSize = 0;
    if (CryptMsgGetParam(msg, CMSG_SIGNER_INFO_PARAM, 0, nullptr, &signerSize) && signerSize) {
        std::vector<unsigned char> buffer(signerSize);
        auto* signer = reinterpret_cast<CMSG_SIGNER_INFO*>(buffer.data());
        if (CryptMsgGetParam(msg, CMSG_SIGNER_INFO_PARAM, 0, signer, &signerSize)) {
            CERT_INFO certInfo{};
            certInfo.Issuer = signer->Issuer;
            certInfo.SerialNumber = signer->SerialNumber;
            PCCERT_CONTEXT cert = CertFindCertificateInStore(store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0,
                                                             CERT_FIND_SUBJECT_CERT, &certInfo, nullptr);
            if (cert) {
                wchar_t name[256]{};
                CertGetNameStringW(cert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 256);
                info.signer = Narrow(name);
                CertFreeCertificateContext(cert);
            }
        }
    }
    CryptMsgClose(msg);
    CertCloseStore(store, 0);
}

std::string HashOf(HANDLE file) {
    LARGE_INTEGER start{};
    if (!SetFilePointerEx(file, start, nullptr, FILE_BEGIN)) return {};
    archive::Sha256 hash;
    std::vector<unsigned char> buffer(1u << 20);
    DWORD got = 0;
    for (;;) {
        if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr)) return {};
        if (!got) break;
        hash.Update(buffer.data(), got);
    }
    SetFilePointerEx(file, start, nullptr, FILE_BEGIN);
    return hash.HexDigest();
}

std::wstring PathOf(HMODULE module) {
    std::wstring path(1024, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
        if (!n) return {};
        if (n < path.size()) {
            path.resize(n);
            return path;
        }
        if (path.size() > 40000) return {};
        path.resize(path.size() * 2);
    }
}

}  // namespace

std::string DllInfo::Version() const {
    char v[64];
    std::snprintf(v, sizeof(v), "%u.%u.%u.%u", version[0], version[1], version[2], version[3]);
    return v;
}

bool Trusted(const DllInfo& info, const DllRule& rule) {
    if (rule.any) return true;
    for (const std::string_view s : rule.signers)
        if (info.signedByAnyone && !s.empty() && info.signer == s) return true;
    return !rule.sha256.empty() && info.sha256 == rule.sha256;
}

CheckedDll::~CheckedDll() { Free(); }

void CheckedDll::LetGo() {
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    file_ = INVALID_HANDLE_VALUE;
}

void CheckedDll::Free() {
    if (module_) FreeLibrary(module_);
    module_ = nullptr;
    LetGo();
}

bool CheckedDll::No(std::string why) {
    why_ = std::move(why);
    LetGo();
    return false;
}

bool CheckedDll::Check(const std::wstring& dir, const std::wstring& file, const DllRule& rule) {
    Free();
    info_ = {};
    missing_ = false;
    why_.clear();
    path_ = dir + L"\\" + file;
    const std::string name = Narrow(file);
    // Others may read it, and nobody may write, rename or delete it until LetGo: what is checked is what is loaded.
    file_ = CreateFileW(path_.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file_ == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        missing_ = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        if (missing_) return No(name + " is not beside the mod");
        return No(name + " could not be opened (error " + std::to_string(error) + "): something else has it open to change it");
    }
    ReadVersion(path_, info_);
    ReadSignature(path_, file_, info_);
    if (!Trusted(info_, rule) && !rule.sha256.empty()) info_.sha256 = HashOf(file_);
    if (Trusted(info_, rule)) return true;
    if (rule.signers.empty()) return No(name + " is not the one that belongs to this release: not used");
    const std::string whose(rule.signers[0]);
    if (info_.signedByAnyone) return No(name + " is signed by " + info_.signer + ", not by " + whose + ": not used");
    return No(name + " is not from " + whose + (info_.signer.empty() ? ", it has no signature: not used" : ", its signature is not valid: not used"));
}

bool CheckedDll::IsThis(HMODULE module) const {
    if (!module || file_ == INVALID_HANDLE_VALUE) return false;
    const std::wstring path = PathOf(module);
    if (path.empty()) return false;
    HANDLE other = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    if (other == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION a{}, b{};
    const bool same = GetFileInformationByHandle(file_, &a) && GetFileInformationByHandle(other, &b) && a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
                      a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
    CloseHandle(other);
    return same;
}

bool CheckedDll::Load(bool itsFolder) {
    if (module_) return true;
    if (file_ == INVALID_HANDLE_VALUE) return false;
    module_ = LoadLibraryExW(path_.c_str(), nullptr, (itsFolder ? LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR : 0) | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module_) return No("it did not load (error " + std::to_string(GetLastError()) + ")");
    if (!IsThis(module_)) {
        FreeLibrary(module_);
        module_ = nullptr;
        return No("another file of the same name is loaded already, by another mod: not used");
    }
    LetGo();
    return true;
}

DllInfo VersionOfThis() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&VersionOfThis), &self);
    DllInfo info;
    ReadVersion(PathOf(self), info);
    return info;
}

std::wstring OwnModuleDir() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&OwnModuleDir), &self);
    const std::wstring path = PathOf(self);
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

}  // namespace rv::upscale
