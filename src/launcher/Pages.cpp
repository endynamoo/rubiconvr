// The list of the launcher's pages (Pages.h), what Home needs of the start, and the Help page.
#include "launcher/Pages.h"

#include "launcher/InstallUi.h"
#include "launcher/LaunchRules.h"
#include "launcher/MakeSettingsPages.h"
#include "launcher/ReportPage.h"
#include "launcher/Report.h"
#include "launcher/Start.h"
#include "launcher/Update.h"
#include "mod_version.h"

namespace rv::ui {
namespace {


constexpr wchar_t kSource[] = L"https://github.com/endynamoo/rubiconvr";

// --- Help ----------------------------------------------------------------------------------------------------------

class HelpPage : public Page {
public:
    explicit HelpPage(Host& host) : host_(host) {}
    const wchar_t* Name() const override { return L"Help"; }

    void Show(Kit& kit) override {
        const std::wstring source = kSource;
        kit.Title(L"Help", L"Where things are, and what this is.");

        kit.Head(L"Something went wrong");
        if (kit.Deed(L"Tell us", L"Makes one file for us, with private things taken out. Nothing is sent by itself.", L"Report")) host_.Go(L"Report");
        if (kit.Deed(L"Known problems", L"What others have told us.", L"Issues")) host_.Open(source + L"/issues");
        if (kit.Deed(L"The launcher's log", L"What the launcher did at the last starts.", L"Log")) {
            if (!host_.Open(host_.Where().data + L"launcher.log")) host_.Say(L"There is no log yet: nothing was started.");
        }
        kit.Enable(!host_.Where().game.empty() || host_.Picture());
        if (kit.Deed(L"The mod's logs", L"In the game's folder: rubiconvr.log is from the last time you played.", L"Folder")) {
            host_.Open(host_.Where().game);
        }
        kit.Enable(true);
        if (kit.Deed(L"Your backups", L"Your saves from before each start, and your graphics settings.", L"Backups")) {
            host_.Open(host_.Where().data);
        }

        kit.Head(L"About");
        kit.Space(8);
        kit.Say(L"Rubicon Eyes " + Version() + Named() + L" is a fan-made VR mod, free and open source (MIT licence). It plays offline only, "
                L"without the anti-cheat, and never touches it. Steam's own Play button still starts the normal game. "
                L"The mod is not made or supported by the makers of the game.");
        kit.Space(14);
        kit.Row();
        if (kit.Button(L"Source")) host_.Open(source);
        if (kit.Button(L"Licences") && !host_.Open(host_.Where().launcher + L"licences")) {  // the release has them beside it
            host_.Open(source + L"/blob/main/THIRD_PARTY_NOTICES.md");
        }
        kit.EndRow();

        kit.Head(L"Credits");
        kit.Space(8);
        kit.Say(L"Made with the OpenXR loader (The Khronos Group, Apache-2.0), JsonCpp (Baptiste Lepilleur), safetyhook (cursey, "
                L"BSL-1.0), Zydis (Florian Bernd, Joel H\u00F6ner, MIT) and FidelityFX (Advanced Micro Devices, MIT). Sounds "
                L"layered from recordings in the Sonniss GDC 2026 Game Audio Bundle, by 344 Audio, Sonic Bat, SoundBits, "
                L"InMotionAudio and Epic Stock Media.",
                look::kDim, Type::Small);
        kit.Space(8);
        // Not out yet, so no word of NVIDIA's marks here either: their approval comes first. With it, the attribution of docs/DLSS.md ("NVIDIA's licence",
        // supplement 7.1 b) goes in here.
        kit.Say(L"DLSS is built, but not out yet: we wait for NVIDIA's approval.", look::kDim, Type::Small);
        kit.Space(8);
    }

    static std::wstring Version() {
        const std::string commit = RUBICONVR_COMMIT;
        const std::string text = std::string(RUBICONVR_VERSION) + (commit.empty() ? "" : " (" + commit.substr(0, 7) + ")");
        return std::wstring(text.begin(), text.end());  // plain letters only
    }
    // ", "Another Fried Merc"," in Help's sentence
    static std::wstring Named() {
        const std::wstring name = update::ReleaseName(RUBICONVR_VERSION);
        return name.empty() ? L"" : L", \"" + name + L"\",";
    }
    static std::wstring Build() {
        const std::string commit = std::string(RUBICONVR_COMMIT).substr(0, 7);
        return commit.empty() ? L"" : L"   \u00B7   " + std::wstring(commit.begin(), commit.end());
    }

private:
    Host& host_;
};

// --- Home's state: the installer's, and how the last run ended -----------------------------------------------------

report::LastRun g_lastRun;  // from the last look

void Look(Host& host) {
    g_lastRun = report::ReadLastRun(host.Where().data);  // two small files
    LookAgain(host);
}

Stand Now(Host& host) {
    Stand s = StandNow(host);
    if (g_lastRun.bad && !g_lastRun.reported && s.Installed() && s.stage != Stage::GameRunning) {
        Finding f;
        f.level = Level::Note, f.name = L"Last run", f.text = g_lastRun.says, f.fix = L"Report";
        f.mend = [&host] { host.Go(L"Report"); };
        s.findings.push_back(std::move(f));
    }
    return s;
}

}  // namespace

Pages MakePages(Host& host, std::function<void()> beforeStart) {
    HomePage::Parts parts;
    parts.stand = Now;
    parts.look = Look;
    parts.start = [](const std::function<void(const std::wstring&)>& say) {
        std::wstring note;
        const start::Outcome outcome = start::StartInVr(false, [&](const std::wstring& line) {
            if (line == start::kFirstTime) note = line;
            say(line);
        });
        return HomePage::Start{outcome.started, outcome.message, note};
    };
    parts.ended = [] { start::PutBackGraphics(); };
    parts.beforeStart = std::move(beforeStart);
    parts.name = update::TitleOf(RUBICONVR_VERSION);
    parts.version = update::StageOf(RUBICONVR_VERSION) + HelpPage::Build();
    parts.front = MakeFrontParts(host);

    Pages pages;
    auto home = std::make_unique<HomePage>(host, std::move(parts));
    pages.home = home.get();
    pages.all.push_back(std::move(home));
    pages.all.push_back(MakeGraphicsPage(host));
    pages.all.push_back(MakeHeadsetPage(host));
    pages.all.push_back(MakeComfortPage(host));
    pages.all.push_back(MakeCombatPage(host));
    pages.all.push_back(MakeControlsPage(host));
    pages.all.push_back(MakeSystemPage(host));
    pages.all.push_back(MakeUpdatePage(host));
    pages.all.push_back(MakeReportPage(host));
    pages.all.push_back(std::make_unique<HelpPage>(host));
    return pages;
}

}  // namespace rv::ui
