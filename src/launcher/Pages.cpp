// The list of the launcher's pages (Pages.h), what Home needs of the start, and the Help page.
#include "launcher/Pages.h"

#include "launcher/LaunchRules.h"
#include "launcher/Start.h"
#include "mod_version.h"

namespace rv::ui {
namespace {

// This release's name and stage: shown under the title of Home and in Help.
constexpr wchar_t kReleaseName[] = L"Grid 135 Cleanup";
constexpr wchar_t kReleaseStage[] = L"Alpha release candidate 1";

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
        if (kit.Deed(L"Tell us", L"Opens the list of known problems, where you can add yours. Nothing is sent by itself.", L"Issues")) {
            host_.Open(source + L"/issues");
        }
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
        kit.Say(L"Rubicon Eyes " + Version() + L", \"" + kReleaseName + L"\", is a fan-made VR mod, free and open source (MIT licence). It plays offline only, "
                L"without the anti-cheat, and never touches it. Steam's own Play button still starts the normal game. "
                L"The mod is not made or supported by the makers of the game.");
        kit.Space(14);
        kit.Row();
        if (kit.Button(L"Source")) host_.Open(source);
        if (kit.Button(L"Trust")) host_.Open(source + L"/blob/main/docs/TRUST.md");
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
    }

    static std::wstring Version() {
        const std::string commit = RUBICONVR_COMMIT;
        const std::string text = std::string(RUBICONVR_VERSION) + (commit.empty() ? "" : " (" + commit.substr(0, 7) + ")");
        return std::wstring(text.begin(), text.end());  // plain letters only
    }

private:
    Host& host_;
};

// --- Until the installer's part is merged: what the old window knew ---------------------------------------------------

struct Known {
    bool looked = false, found = false, mod = false, running = false;
    start::Headset headset;
};
Known g_known;

Stand StandHere(Host&) {
    Stand s;
    s.big.word = L"Play";
    const Known& k = g_known;
    s.stage = !k.looked ? Stage::Looking : !k.found ? Stage::NoGame : k.running ? Stage::GameRunning : k.mod ? Stage::Ready : Stage::Wrong;
    s.line = s.stage == Stage::Looking       ? L"Looking for the game."
             : s.stage == Stage::NoGame      ? L"Armored Core VI was not found in your Steam libraries. Install it with Steam."
             : s.stage == Stage::GameRunning ? L"The game is running. You can close this window."
             : s.stage == Stage::Wrong       ? L"rubiconvr.asi is missing beside this program. Unzip the download again."
             : k.headset.found               ? L"Ready. Put your headset on and press Play."
                                             : L"Ready. " + k.headset.why;
    const Level wait = Level::Wait;
    s.findings = {{!k.looked ? wait : k.found ? Level::Good : Level::Bad, L"Game", !k.looked ? L"Looking" : k.found ? L"Found" : L"Not found"},
                  {!k.looked ? wait : k.headset.found ? Level::Good : Level::Note, L"Headset",
                   !k.looked ? L"Looking" : k.headset.found ? start::Wide(k.headset.runtime) : L"No answer yet"},
                  {!k.looked ? wait : k.mod ? Level::Good : Level::Bad, L"Mod", HelpPage::Version()}};
    return s;
}

void LookHere(Host& host) {
    auto now = std::make_shared<Known>();
    host.Work(
        [now] {
            now->found = !start::FindGame().dir.empty();
            now->mod = start::Exists(start::ExeDir() + launch::kModFile);
            now->running = start::GameRunning();
            if (!now->running) now->headset = start::ProbeHeadset(20);
            now->looked = true;
        },
        [now, &host] {
            g_known = *now;
            host.Redraw();
        });
}

}  // namespace

Pages MakePages(Host& host, std::function<void()> beforeStart) {
    HomePage::Parts parts;
    parts.stand = StandHere;
    parts.look = LookHere;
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
    parts.name = kReleaseName;
    parts.version = std::wstring(kReleaseStage) + L"   \u00B7   " + HelpPage::Version();

    Pages pages;
    auto home = std::make_unique<HomePage>(host, std::move(parts));
    pages.home = home.get();
    pages.all.push_back(std::move(home));
    pages.all.push_back(std::make_unique<HelpPage>(host));
    return pages;
}

}  // namespace rv::ui
