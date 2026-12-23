// The installer's part of the launcher's window (InstallUi.h), on the real PC.
#include "launcher/InstallUi.h"

#include <windows.h>

#include "dlss_terms.h"
#include "launcher/CardWin.h"
#include "launcher/InstallFlow.h"
#include "launcher/InstallWin.h"
#include "launcher/Start.h"
#include "launcher/SystemInfoWin.h"
#include "launcher/UpdateWin.h"
#include "mod_version.h"

namespace rv::ui {
namespace {

class RealPc final : public Pc {
public:
    install::Files& Files() override { return files_; }
    update::Http& Web() override { return web_; }
    std::string Version() override { return RUBICONVR_VERSION; }
    std::wstring ModFolder() override { return install::ModFolder(); }
    std::wstring SavesFolder() override { return install::SavesFolder(); }
    std::wstring Shortcut() override { return install::ShortcutPath(); }
    std::wstring Stamp() override { return install::StampNow(); }
    std::wstring Profile() override { return sysinfo::ProfileFolder(); }
    void Gather(const Places& at, preflight::Facts* f) override { preflight::Gather(files_, {at.launcher, at.game, at.data, SavesFolder()}, f); }
    void AskHeadset(preflight::Facts* f) override {
        const start::Headset h = start::ProbeHeadset(20);
        f->answer = h.found ? preflight::Answer::Found : h.runtime.empty() ? preflight::Answer::Silent : preflight::Answer::NoHeadset;
        f->headset = start::Wide(h.system);
        f->eyeWidth = h.eyeWidth;
        f->eyeHeight = h.eyeHeight;
    }
    sysinfo::Lines System() override { return sysinfo::Collect(); }
    std::vector<card::Card> Cards() override { return card::Cards(); }
    std::wstring DlssTerms() override { return start::Wide(kDlssTerms); }
    bool MakeShortcut(const std::wstring& exe, const std::wstring& link) override { return install::MakeShortcut(exe, link); }
    bool StartAfterThis(const std::wstring& exe) override { return install::StartAfterThis(exe); }
    bool ShowSelected(const std::wstring& path) override { return install::ShowSelected(path); }
    void LeaveFolder() override {
        wchar_t windows[MAX_PATH]{};
        if (GetSystemDirectoryW(windows, MAX_PATH)) SetCurrentDirectoryW(windows);
    }
    void StopLog() override { start::StopLog(); }
    std::string ReadIni() override { return start::ReadText(Ini()); }
    bool WriteIni(const std::string& text) override { return start::WriteWhole(Ini(), text); }

private:
    static std::wstring Ini() { return start::DataDir() + L"launcher.ini"; }
    install::WinFiles files_;
    update::WinHttp web_;
};

RealPc g_pc;

// One for the window's life.
Installer& For(Host& host) {
    static Installer installer(host, g_pc);
    return installer;
}

void Print(const std::wstring& text) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) {
        AttachConsole(ATTACH_PARENT_PROCESS);
        out = GetStdHandle(STD_OUTPUT_HANDLE);
    }
    const std::string line = start::Utf8(text) + "\r\n";
    DWORD written = 0;
    if (out && out != INVALID_HANDLE_VALUE) WriteFile(out, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
}

}  // namespace

Stand StandNow(Host& host) { return For(host).Now(); }
void LookAgain(Host& host) { For(host).Look(); }
UpscalerDesk UpscalersFor(Host& host) { return For(host).Upscalers(); }
std::unique_ptr<Page> MakeSystemPage(Host& host) { return std::make_unique<SystemPage>(host, For(host)); }
std::unique_ptr<Page> MakeUpdatePage(Host& host) { return std::make_unique<UpdatePage>(host, For(host), install::WidenAscii(g_pc.Version())); }

bool HandOver() {
    if (install::WaitForOld()) return false;
    const std::wstring here = start::ExeDir(), mod = install::ModFolder();
    install::WinFiles files;
    if (mod.empty() || install::Lower(here) == install::Lower(mod) || !files.Exists(mod + install::kLauncherFile)) return false;
    const setup::Where where = setup::WhereAmI(false, install::Verify(files, here));
    if (where == setup::Where::Development) return false;
    const install::Report installed = install::Verify(files, mod);
    if (!setup::HandOver(where, g_pc.Version(), installed)) return false;
    start::Log("install: version %s is installed and whole: it takes over from this %s", installed.version.c_str(), RUBICONVR_VERSION);
    return install::StartAfterThis(mod + install::kLauncherFile);
}

bool InstallWords(int argc, wchar_t** argv, int& exitCode) {
    bool check = false;
    for (int i = 1; argv && i < argc; ++i) check = check || launch::IEquals(argv[i], L"--check");
    if (!check) return false;
    install::WinFiles files;
    preflight::Facts f;
    f.version = g_pc.Version();
    const std::wstring here = start::ExeDir();
    f.files = install::Verify(files, here);
    const setup::Where where = setup::WhereAmI(install::Lower(here) == install::Lower(install::ModFolder()), f.files);
    f.installed = where == setup::Where::Installed || where == setup::Where::Development;
    preflight::Gather(files, {here, start::FindGame().dir, start::DataDir(), install::SavesFolder()}, &f);
    const auto checks = preflight::WorstFirst(preflight::Checks(f));
    constexpr const wchar_t* words[] = {L"ok       ", L"-        ", L"warning  ", L"STOP     "};
    for (const preflight::Check& c : checks) {
        if (c.id != preflight::Id::Headset) Print(words[static_cast<int>(c.level)] + c.name + L": " + c.Text());
    }
    exitCode = preflight::Worst(checks) == preflight::Level::Stop ? 1 : 0;
    return true;
}

}  // namespace rv::ui
