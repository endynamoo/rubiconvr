// The settings pages with the real disk and the real headset (SettingsPages.h, ControlsPage.h, docs/LAUNCHER-SETTINGS.md).
// Written: %LOCALAPPDATA%\RubiconVR\launcher.ini. Read only: the switch files beside the game, and its last log.
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "input/StickReader.h"
#include "launcher/ControlsPage.h"
#include "launcher/InstallUi.h"
#include "launcher/MakeSettingsPages.h"
#include "launcher/SettingsPages.h"
#include "launcher/SettingsStart.h"
#include "launcher/Start.h"

namespace rv::ui {
namespace {

std::wstring IniPath() { return start::DataDir() + L"launcher.ini"; }

// The flight sticks for the Controls page, read on a thread of its own: looking for them can take a tenth of a second. It ends when nobody asked for two.
class StickWatch {
public:
    // The launcher closes. A driver that hangs must not keep it in the task list: a second, then without it.
    void End() {
        stop_ = true;
        if (!thread_.joinable()) return;
        if (WaitForSingleObject(thread_.native_handle(), 1000) == WAIT_OBJECT_0) thread_.join();
        else thread_.detach();
    }
    std::vector<sticks::Live> Now() {
        asked_ = GetTickCount64();
        if (!runs_.exchange(true)) {
            if (thread_.joinable()) thread_.join();
            thread_ = std::thread([this] { Run(); });
        }
        const std::lock_guard<std::mutex> hold(lock_);
        return now_;
    }

private:
    void Run() {
        sticks::Reader reader;
        ULONGLONG looked = 0;
        while (!stop_ && GetTickCount64() - asked_ < 2000) {
            if (const ULONGLONG t = GetTickCount64(); !looked || t - looked > 1000) looked = t, reader.Look();
            std::vector<sticks::Live> now = reader.Read();
            {
                const std::lock_guard<std::mutex> hold(lock_);
                now_ = std::move(now);
            }
            Sleep(15);
        }
        runs_ = false;
    }
    std::mutex lock_;
    std::vector<sticks::Live> now_;
    std::atomic<ULONGLONG> asked_{0};
    std::atomic<bool> runs_{false}, stop_{false};
    std::thread thread_;
};
StickWatch& g_sticks = *new StickWatch;  // never taken down: its thread may outlive the window by that second
struct AtTheEnd {
    ~AtTheEnd() { g_sticks.End(); }
} g_atTheEnd;

SettingsDesk Desk(Host& host) {
    SettingsDesk desk;
    desk.read = [&host](settings::Parts* parts, std::string* ini) {
        *parts = settings::ReadParts(host.Where().game);
        *ini = start::ReadText(IniPath());
    };
    desk.change = [](const std::function<std::string(std::string)>& f) {
        if (start::DataDir().empty()) return false;
        const std::string was = start::ReadText(IniPath());
        // There, but not to be read (somebody holds it, or it is no text of ours): not written over.
        if (was.empty() && start::Exists(IniPath()) && settings::SizeOf(IniPath()) != 0) return false;
        const std::string now = f(was);
        return now == was || start::WriteWhole(IniPath(), now);
    };
    desk.log = [](const std::wstring& game) { return game.empty() ? std::string{} : start::ReadText(game + L"rubiconvr.log"); };
    desk.sticks = [] { return g_sticks.Now(); };
    return desk;
}

}  // namespace

FrontParts MakeFrontParts(Host& host) { return {Desk(host), UpscalersFor(host), [](int percent) { start::g_scale = percent; }}; }

std::unique_ptr<Page> MakeGraphicsPage(Host& host) {
    GraphicsPage::Parts parts;
    parts.scaled = [](int percent) { start::g_scale = percent; };
    parts.restore = [] { return start::RestoreGraphics(); };
    return std::make_unique<GraphicsPage>(host, Desk(host), UpscalersFor(host), std::move(parts));
}

std::unique_ptr<Page> MakeHeadsetPage(Host& host) {
    return std::make_unique<HeadsetPage>(host, Desk(host), [&host, game = host.Where().game] {
        HeadsetSeen seen;
        const start::Headset h = start::ProbeHeadset(20);
        seen.found = h.found;
        seen.headset = start::Wide(h.system);
        seen.software = start::Wide(h.runtime);
        seen.size = std::to_wstring(h.eyeWidth) + L" x " + std::to_wstring(h.eyeHeight) + L" for each eye";
        seen.why = h.why;
        if (!game.empty()) seen.rate = RateFromLog(start::ReadText(game + L"rubiconvr.log"));
        return seen;
    });
}

std::unique_ptr<Page> MakeComfortPage(Host& host) { return std::make_unique<ComfortPage>(host, Desk(host)); }
std::unique_ptr<Page> MakeCombatPage(Host& host) { return std::make_unique<CombatPage>(host, Desk(host)); }
std::unique_ptr<Page> MakeControlsPage(Host& host) { return std::make_unique<ControlsPage>(host, Desk(host)); }

}  // namespace rv::ui
