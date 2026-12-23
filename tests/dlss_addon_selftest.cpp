// The mod's side of the DLSS add-on (src/upscale/DlssLoad.h, DlssAddon.h) against a stand-in for rubiconvr_dlss.dll (tests/fake_dlss_addon.cpp): it is
// loaded only when it is the right file and the right version; whatever it does wrong ends in a reason and not in the end of the game; and the two
// features of upscale/DlssEyes.h work through its table. Nothing of NVIDIA's is here. Run: build\bin\dlss_addon_selftest.exe
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "upscale/CheckedDll.h"
#include "upscale/DlssEyes.h"
#include "upscale/DlssLoad.h"

using namespace rv;
using namespace rv::upscale;
using namespace rv::upscale::dlss;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
std::vector<std::string> g_log;
}  // namespace
namespace rv {
void Log(const char* fmt, ...) {
    char line[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    g_log.push_back(line);
}
}  // namespace rv

namespace {
bool Logged(const char* words) {
    for (const std::string& l : g_log)
        if (l.find(words) != std::string::npos) return true;
    return false;
}
bool Has(const std::string& s, const char* words) { return s.find(words) != std::string::npos; }

template <class T>
T* Fake(uintptr_t n) {
    return reinterpret_cast<T*>(n);  // the stand-in never looks into them
}
const InputShape kShape = [] {
    InputShape s;
    s.hdr = false;
    s.nonLinear = true;
    return s;
}();

// The way of upscale/DlssStereo.cpp, on an NVIDIA card that is not there.
struct Way {
    std::unique_ptr<Addon> addon = std::make_unique<Addon>();
    std::unique_ptr<Runtime> runtime;
    std::unique_ptr<Eyes> eyes;
    AddonState state;
    bool Go(const std::wstring& dir, const char* sha, const DllInfo& mod = {}) {
        addon->Check(dir, sha, mod);
        state.there = !addon->Missing();
        state.good = addon->Open();
        state.why = addon->Why();
        runtime = std::make_unique<Runtime>(state.good ? addon.get() : nullptr);
        const bool ready = runtime->Start(Fake<ID3D12Device>(8), {nullptr, true, kVendorNvidia}, state, {dir, dir}, {true, true, "310.9.16.0"});
        eyes = std::make_unique<Eyes>(*runtime);
        return ready;
    }
    bool Make() {
        EyesConfig c;
        c.eye = {1500, 1200};
        c.render = {1000, 800};
        c.shape = kShape;
        return eyes->Create(Fake<ID3D12GraphicsCommandList>(16), c);
    }
    uint32_t Draw(int eye) {
        EyeInputs in;
        in.list = Fake<ID3D12GraphicsCommandList>(16);
        in.color = Fake<ID3D12Resource>(32), in.depth = Fake<ID3D12Resource>(48), in.motionVectors = Fake<ID3D12Resource>(64), in.output = Fake<ID3D12Resource>(80);
        in.render = {1000, 800};
        in.mvScale = {1, 1};
        return eyes->Dispatch(eye, in);
    }
};
}  // namespace

int main() {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring dir = std::wstring(temp) + L"rubiconvr_dlss_addon_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring file = dir + L"\\" + kAddonFile;
    const auto how = [](const char* what) { SetEnvironmentVariableA("RV_FAKE_DLSS", what); };
    how(nullptr);
    {
        Way w;
        Check(!w.Go(dir, "") && w.runtime->State() == Why::AddonMissing && Has(w.runtime->Text(), "the DLSS add-on is not installed"), "no add-on: DLSS is off, and says so");
        Check(!w.Make() && w.Draw(0) == kNgxNotInitialized, "... and nothing can be made or drawn with it");
    }
    if (!CopyFileW((OwnModuleDir() + L"\\fakes\\fake_dlss_addon.dll").c_str(), file.c_str(), TRUE)) {
        std::printf("FAIL: tests/fake_dlss_addon.cpp's DLL is not at fakes\\fake_dlss_addon.dll beside this program\n");
        return 1;
    }
    std::string sha;
    {
        CheckedDll d;
        DllRule none;
        none.sha256 = "0";
        d.Check(dir, kAddonFile, none);
        sha = d.Info().sha256;
    }
    {
        Way w;
        Check(!w.Go(dir, "d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e") && w.runtime->State() == Why::AddonBad &&
                  Has(w.runtime->Text(), "rubiconvr_dlss.dll is not the one that belongs to this release") && !GetModuleHandleW(file.c_str()),
              "not the add-on that belongs to this mod: not even loaded");
    }
    {
        Way w;
        Check(w.Go(dir, sha.c_str()) && w.runtime->Ready() && w.addon->Opened(), "the right one: checked by its hash, loaded, started through its table");
        Check(Logged("a line with ...\\x.log in it") && !Logged("Jane"), "its lines come into the log, without folders");
        Check(w.Make() && w.eyes->Mode() == DlssMode::Quality && Logged("two features made") && Logged("123 MB"), "two features made");
        Check(w.Draw(0) == 0 && w.Draw(1) == 0 && !w.eyes->Show(0) && w.Draw(0) == 0 && w.eyes->Show(0), "both eyes drawn; the first picture not shown");
        const auto calls = reinterpret_cast<int(__cdecl*)()>(GetProcAddress(GetModuleHandleW(file.c_str()), "fake_calls"));
        const int before = calls ? calls() : 0;
        w.eyes.reset();
        w.runtime.reset();
        Check(calls && calls() == before + 3, "the end: both features released, then NGX stopped");
    }
    {
        DllInfo mod;
        mod.version[1] = 4;
        Way w;
        Check(!w.Go(dir, "", mod) && w.runtime->State() == Why::AddonBad && Has(w.runtime->Text(), "is of version 0.0.0.0, the mod of 0.4.0.0") &&
                  !GetModuleHandleW(file.c_str()),
              "copied in by hand from another release: not loaded, and the reason names both versions");
    }
    {
        how("old");
        Way w;
        Check(!w.Go(dir, "") && w.runtime->State() == Why::AddonBad && Has(w.runtime->Text(), "does not fit this mod") && !w.addon->Opened(),
              "its table is of another version: refused, with one reason");
        how("size");
        Way s;
        Check(!s.Go(dir, "") && Has(s.runtime->Text(), "does not fit this mod"), "a table of another size: the same");
    }
    {
        how("start");
        Way w;
        g_log.clear();
        Check(!w.Go(dir, "") && !w.runtime->Ready() && Logged("its start threw an exception"), "it throws when it is started: off, and we are still here");
        std::printf("      %s\n", w.runtime->Text().c_str());
    }
    {
        how("make");
        Way w;
        Check(w.Go(dir, "") && !w.Make() && !w.eyes->Ready(), "it throws when a feature is made: none");
        how(nullptr);
        Check(w.Make() && w.Draw(0) == 0, "... and may be asked again after an exception");
    }
    {
        how("draw");
        Way w;
        Check(w.Go(dir, "") && w.Make() && w.Draw(0) == kNgxThrew, "it crashes while it draws: a code");
        const auto calls = reinterpret_cast<int(__cdecl*)()>(GetProcAddress(GetModuleHandleW(file.c_str()), "fake_calls"));
        const int before = calls ? calls() : 0;
        how(nullptr);
        Check(w.Draw(1) == kNgxThrew && !w.Make(), "after a crash it is not called again");
        w.eyes.reset();
        w.runtime.reset();
        Check(calls && calls() == before && Logged("nothing of it is called again in this run"), "... not even to clean up");
    }
    {
        how("load");
        Way w;
        const bool ready = w.Go(dir, "");
        std::printf("      %s\n", w.runtime->Text().c_str());
        Check(!ready && w.runtime->State() == Why::AddonBad && Has(w.runtime->Text(), "rubiconvr_dlss.dll"), "it crashes while it is loaded: off, and we are still here");
    }
    how(nullptr);
    for (const std::string& l : g_log)
        if (Has(l, ":\\")) Check(false, ("a folder in the log: " + l).c_str());
    if (g_failures)
        for (const std::string& l : g_log) std::printf("      log: %s\n", l.c_str());
    // Every Way has let go of the file by now.
    Check(DeleteFileW(file.c_str()) != 0, "the file is free again");
    RemoveDirectoryW(dir.c_str());
    std::printf(g_failures ? "FAILED (%d failure(s))\n" : "all ok (a stand-in: neither the add-on nor DLSS ran)\n", g_failures);
    return g_failures ? 1 : 0;
}
