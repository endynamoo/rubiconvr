#pragma once

// Somebody's DLL from beside the mod, loaded only if it is what it says it is (docs/UPSCALE.md "Whose file it is"): AMD's upscaler, NVIDIA's,
// and our own add-on around that. In this order, and nobody can put another file in its place on the way:
//
//   Check  opens it so that nobody can write, rename or delete it while it is held; reads its version and its signature; judges.
//   Load   by its full path, never by a search; then looks whether what Windows handed us is that very file, and not one of the same name
//          that another mod has loaded; only then lets go of it.
//
// Check is slow (all of the file is read; revocation is not asked for online): never on the game's or the XR thread. No log lines here, and no
// folder in any text: the caller logs Why() and Info().

#include <windows.h>

#include <string>
#include <string_view>
#include <vector>

namespace rv::upscale {

struct DllInfo {
    unsigned version[4] = {};     // the file version (1.0.1.41314 for AMD's SDK 1.1.4)
    std::string company;          // the version block's CompanyName
    std::string description;      // FileDescription
    bool signedByAnyone = false;  // an Authenticode signature that verifies
    std::string signer;           // its signer's name
    long trust = 0;               // WinVerifyTrust's result (0: valid)
    std::string sha256;           // read only when the signature does not settle it
    std::string Version() const;
};

// Whom to trust: a valid signature by one of `signers` (the whole name), or this very file (`sha256`, lower case). `any`: whatever it is,
// for the player named it (its info says what it is).
struct DllRule {
    std::vector<std::string_view> signers;
    std::string_view sha256;
    bool any = false;
};
// Pure. `info.sha256` empty: not read yet, so it does not match.
bool Trusted(const DllInfo& info, const DllRule& rule);

class CheckedDll {
public:
    CheckedDll() = default;
    ~CheckedDll();
    CheckedDll(const CheckedDll&) = delete;
    CheckedDll& operator=(const CheckedDll&) = delete;

    // <dir>\<file>, dir without a trailing slash. True: it is there, held and trusted. False: Why() says it in a few words.
    bool Check(const std::wstring& dir, const std::wstring& file, const DllRule& rule);
    // After a Check that said yes. `itsFolder`: its own dependencies may lie beside it (a file the player named); else only the system's.
    bool Load(bool itsFolder);
    // For a file that somebody else loads: held until LetGo.
    bool Held() const { return file_ != INVALID_HANDLE_VALUE; }
    void LetGo();
    void Free();  // the module as well

    HMODULE Module() const { return module_; }
    const DllInfo& Info() const { return info_; }
    const std::string& Why() const { return why_; }
    bool Missing() const { return missing_; }  // the last Check found no such file
    // Is `module` this file (while it is held)? For one that somebody else loaded.
    bool IsThis(HMODULE module) const;

private:
    bool No(std::string why);

    std::wstring path_;
    HANDLE file_ = INVALID_HANDLE_VALUE;
    HMODULE module_ = nullptr;
    DllInfo info_;
    std::string why_;
    bool missing_ = false;
};

// The folder of the module this code is in (rubiconvr.asi in the game; the test's exe in a self-test), without a trailing slash.
std::wstring OwnModuleDir();
// ... and that module's own version block.
DllInfo VersionOfThis();

}  // namespace rv::upscale
