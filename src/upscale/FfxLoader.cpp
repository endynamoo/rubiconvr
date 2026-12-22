// The FidelityFX API DLL from beside the mod (upscale/FfxLoader.h). Written new for Rubicon Eyes.
#include "upscale/FfxLoader.h"

#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

#include <cstdio>
#include <vector>

#include "common/Log.h"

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

void ReadVersion(const std::wstring& path, FfxDllInfo& info) {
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

// WinVerifyTrust on the file (embedded signature), no online revocation check; then the signer's name
// from the signature's certificate.
void ReadSignature(const std::wstring& path, FfxDllInfo& info) {
    WINTRUST_FILE_INFO file{};
    file.cbStruct = sizeof(file);
    file.pcwszFilePath = path.c_str();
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
    info.amdSigned = info.signedByAnyone && info.signer.find("Advanced Micro Devices") != std::string::npos;
}

}  // namespace

std::wstring OwnModuleDir() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&OwnModuleDir), &self);
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(self, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : dir.substr(0, slash);
}

FfxDllInfo ReadDllInfo(const std::wstring& path) {
    FfxDllInfo info;
    info.path = path;
    ReadVersion(path, info);
    ReadSignature(path, info);
    return info;
}

bool FfxLoader::Load(const std::wstring& dir, const wchar_t* file) {
    if (module_) return true;
    failure_.clear();
    const std::wstring path = dir + L"\\" + (file ? file : kFfxDllName);
    const std::string where = Narrow(path);
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        failure_ = "no DLL";
        Log("fsr: off: %s is not there (FSR per eye needs AMD's FidelityFX API DLL beside the mod)", where.c_str());
        return false;
    }
    info_ = ReadDllInfo(path);
    Log("fsr: %s: version %u.%u.%u.%u, %s, %s; signature %s%s%s (0x%08lX)", where.c_str(), info_.version[0],
        info_.version[1], info_.version[2], info_.version[3], info_.company.empty() ? "no company" : info_.company.c_str(),
        info_.description.empty() ? "no description" : info_.description.c_str(),
        info_.signedByAnyone ? "valid, by " : "NOT valid", info_.signedByAnyone ? info_.signer.c_str() : "",
        info_.signedByAnyone && !info_.amdSigned ? " (not AMD: a swapped-in DLL; AMD's driver upgrade to FSR 4 needs AMD's)" : "",
        static_cast<unsigned long>(info_.trust));
    // By full path; its own dependencies from its folder, then the system's.
    module_ = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module_) {
        failure_ = "LoadLibrary failed";
        Log("fsr: off: %s did not load (error %lu)", where.c_str(), GetLastError());
        return false;
    }
    CreateContext = reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(module_, "ffxCreateContext"));
    DestroyContext = reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(module_, "ffxDestroyContext"));
    Configure = reinterpret_cast<PfnFfxConfigure>(GetProcAddress(module_, "ffxConfigure"));
    Query = reinterpret_cast<PfnFfxQuery>(GetProcAddress(module_, "ffxQuery"));
    Dispatch = reinterpret_cast<PfnFfxDispatch>(GetProcAddress(module_, "ffxDispatch"));
    if (!CreateContext || !DestroyContext || !Configure || !Query || !Dispatch) {
        Log("fsr: off: %s lacks a FidelityFX API entry point (create %d, destroy %d, configure %d, query %d, dispatch %d)",
            where.c_str(), CreateContext != nullptr, DestroyContext != nullptr, Configure != nullptr, Query != nullptr,
            Dispatch != nullptr);
        failure_ = "missing entry points";
        Unload();
        return false;
    }
    Log("fsr: the FidelityFX API is loaded from %s", where.c_str());
    return true;
}

void FfxLoader::Unload() {
    if (module_) FreeLibrary(module_);
    module_ = nullptr;
    CreateContext = nullptr;
    DestroyContext = nullptr;
    Configure = nullptr;
    Query = nullptr;
    Dispatch = nullptr;
}

}  // namespace rv::upscale
